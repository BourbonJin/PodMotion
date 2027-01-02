// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace backend_status {

enum class Phase : std::uint8_t {
    unknown = 0,
    starting,
    waiting_adapter,
    waiting_usbip,
    activating_winusb,
    winusb_reboot_required,
    enumerating,
    ready,
    retrying,
    rolled_back,
    rolled_back_reboot_required,
    rollback_failed,
    stopped,
};

inline constexpr std::string_view phase_name(Phase phase) noexcept {
    switch (phase) {
        case Phase::starting: return "starting";
        case Phase::waiting_adapter: return "waiting_adapter";
        case Phase::waiting_usbip: return "waiting_usbip";
        case Phase::activating_winusb: return "activating_winusb";
        case Phase::winusb_reboot_required: return "winusb_reboot_required";
        case Phase::enumerating: return "enumerating";
        case Phase::ready: return "ready";
        case Phase::retrying: return "retrying";
        case Phase::rolled_back: return "rolled_back";
        case Phase::rolled_back_reboot_required: return "rolled_back_reboot_required";
        case Phase::rollback_failed: return "rollback_failed";
        case Phase::stopped: return "stopped";
        case Phase::unknown: break;
    }
    return "unknown";
}

inline constexpr Phase parse_phase(std::string_view text) noexcept {
    if (text == "starting") return Phase::starting;
    if (text == "waiting_adapter") return Phase::waiting_adapter;
    if (text == "waiting_usbip") return Phase::waiting_usbip;
    if (text == "activating_winusb") return Phase::activating_winusb;
    if (text == "winusb_reboot_required") return Phase::winusb_reboot_required;
    if (text == "enumerating") return Phase::enumerating;
    if (text == "ready") return Phase::ready;
    if (text == "retrying") return Phase::retrying;
    if (text == "rolled_back") return Phase::rolled_back;
    if (text == "rolled_back_reboot_required") return Phase::rolled_back_reboot_required;
    if (text == "rollback_failed") return Phase::rollback_failed;
    if (text == "stopped") return Phase::stopped;
    return Phase::unknown;
}

inline std::string sanitize_stage_token(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() < 64 ? raw.size() : 64);
    for (char ch : raw) {
        if (out.size() >= 64) break;
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == ':';
        out.push_back(ok ? ch : '-');
    }
    return out;
}

// One USB/IP attachment. A brief loss must re-arm the warm-up period
// without reverting to the more generous first-enumeration timeout.
struct RadioReadiness {
    bool ready = false;
    bool published_ready = false;
    std::optional<std::uint64_t> ready_since;
    std::uint64_t unstable_since;

    explicit RadioReadiness(std::uint64_t now) : unstable_since(now) {}

    bool stable(bool healthy, std::uint64_t now) {
        if (!healthy) {
            // Stable polling is five seconds apart. Give a loss its full
            // recovery window from the first bad poll, not the last good one.
            if (published_ready) unstable_since = now;
            ready_since.reset();
            published_ready = false;
            return false;
        }
        if (!ready_since) ready_since = now;
        if (now - *ready_since < 2500) return false;
        ready = true;
        return true;
    }

    bool timed_out(std::uint64_t now) const {
        return now - unstable_since >= (ready ? 15000u : 40000u);
    }
};

struct RuntimeSnapshot {
    std::uint32_t pid = 0;
    std::uint64_t session = 0;
    std::uint64_t boot_uptime_ms = 0;
    Phase phase = Phase::unknown;
    unsigned usbip_port = 0;
    unsigned failures = 0;
    std::string stage;
};

inline std::string format_runtime_status(const RuntimeSnapshot& snap) {
    std::string out;
    out.reserve(256);
    out += "[runtime]\nversion=1\npid=";
    out += std::to_string(snap.pid);
    out += "\nsession=";
    out += std::to_string(snap.session);
    out += "\nboot_uptime_ms=";
    out += std::to_string(snap.boot_uptime_ms);
    out += "\nphase=";
    out += phase_name(snap.phase);
    out += "\nusbip_port=";
    out += std::to_string(snap.usbip_port);
    out += "\nfailures=";
    out += std::to_string(snap.failures);
    out += "\nstage=";
    out += sanitize_stage_token(snap.stage);
    out += '\n';
    return out;
}

namespace detail {
inline std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
    return sv;
}

template <class UInt>
inline bool parse_uint(std::string_view sv, UInt& out) noexcept {
    if (sv.empty()) return false;
    UInt val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val, 10);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) return false;
    out = val;
    return true;
}
}  // namespace detail

inline std::optional<RuntimeSnapshot> parse_runtime_status(std::string_view content) {
    RuntimeSnapshot snap{};
    bool has_version = false;
    bool has_pid = false;
    bool has_phase = false;
    while (!content.empty()) {
        const auto nl = content.find('\n');
        const auto raw_line = nl == std::string_view::npos ? content : content.substr(0, nl);
        content = nl == std::string_view::npos ? std::string_view{} : content.substr(nl + 1);
        const auto line = detail::trim_ascii(raw_line);
        if (line.empty() || line.front() == ';' || line.front() == '#' || line.front() == '[') continue;
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const auto key = detail::trim_ascii(line.substr(0, eq));
        const auto val = detail::trim_ascii(line.substr(eq + 1));
        if (key == "version") {
            unsigned ver = 0;
            if (!detail::parse_uint(val, ver) || ver != 1) return std::nullopt;
            has_version = true;
        } else if (key == "pid") {
            if (!detail::parse_uint(val, snap.pid) || snap.pid == 0) return std::nullopt;
            has_pid = true;
        } else if (key == "session") {
            if (!detail::parse_uint(val, snap.session)) return std::nullopt;
        } else if (key == "boot_uptime_ms") {
            if (!detail::parse_uint(val, snap.boot_uptime_ms)) return std::nullopt;
        } else if (key == "phase") {
            snap.phase = parse_phase(val);
            if (snap.phase == Phase::unknown) return std::nullopt;
            has_phase = true;
        } else if (key == "usbip_port") {
            if (!detail::parse_uint(val, snap.usbip_port)) return std::nullopt;
        } else if (key == "failures") {
            if (!detail::parse_uint(val, snap.failures)) return std::nullopt;
        } else if (key == "stage") {
            snap.stage = sanitize_stage_token(val);
        }
    }
    if (!has_version || !has_pid || !has_phase) return std::nullopt;
    return snap;
}

enum class UiBackendStatus : std::uint8_t {
    ready = 0,
    query_failed,
    legacy_present,
    not_installed,
    oem_reboot_required,
    rolled_back,
    rollback_failed,
    winusb_reboot_required,
    stopped,
    waiting_adapter,
    retrying,
    enumerating,
    transitioning,
};

struct ObservedBackend {
    // Win32 SERVICE_* codes: 0 = not installed, 1 = STOPPED, 4 = RUNNING, 7 = PAUSED, 0xFFFFFFFF = query failed.
    std::uint32_t service_state = 0xFFFFFFFFu;
    std::uint32_t service_pid = 0;
    bool pipe_ready = false;
    bool legacy_present = false;
    bool rollback_flag = false;
    bool winusb_reboot_flag = false;
    bool oem_reboot_flag = false;
    std::optional<RuntimeSnapshot> snapshot;
};

inline UiBackendStatus resolve_ui_status(const ObservedBackend& obs) noexcept {
    constexpr std::uint32_t kQueryFailed = 0xFFFFFFFFu;
    constexpr std::uint32_t kStopped = 1u;
    constexpr std::uint32_t kRunning = 4u;
    constexpr std::uint32_t kPaused = 7u;

    if (obs.service_state == kQueryFailed) return UiBackendStatus::query_failed;
    if (obs.legacy_present && obs.service_state == 0) return UiBackendStatus::legacy_present;

    if (obs.service_state != kRunning) {
        const Phase snap_phase = obs.snapshot ? obs.snapshot->phase : Phase::unknown;
        if (obs.oem_reboot_flag || snap_phase == Phase::rolled_back_reboot_required) {
            return UiBackendStatus::oem_reboot_required;
        }
        if (snap_phase == Phase::rollback_failed) {
            return UiBackendStatus::rollback_failed;
        }
        if (obs.rollback_flag || snap_phase == Phase::rolled_back) {
            return UiBackendStatus::rolled_back;
        }
        if (obs.winusb_reboot_flag || snap_phase == Phase::winusb_reboot_required) {
            return UiBackendStatus::winusb_reboot_required;
        }
        if (obs.service_state == 0) return UiBackendStatus::not_installed;
        if (obs.service_state == kStopped || obs.service_state == kPaused) return UiBackendStatus::stopped;
        return UiBackendStatus::transitioning;
    }

    // Service is RUNNING: validate that any runtime-status.ini belongs to the live service PID.
    if (obs.snapshot) {
        if (obs.service_pid != 0 && obs.snapshot->pid != obs.service_pid) {
            return UiBackendStatus::enumerating;
        }
        const Phase phase = obs.snapshot->phase;
        if (phase == Phase::winusb_reboot_required || obs.winusb_reboot_flag) {
            return UiBackendStatus::winusb_reboot_required;
        }
        if (phase == Phase::rolled_back_reboot_required || obs.oem_reboot_flag) {
            return UiBackendStatus::oem_reboot_required;
        }
        if (phase == Phase::rollback_failed) return UiBackendStatus::rollback_failed;
        if (phase == Phase::rolled_back || obs.rollback_flag) return UiBackendStatus::rolled_back;
        if (phase == Phase::waiting_adapter) return UiBackendStatus::waiting_adapter;
        if (phase == Phase::retrying) return UiBackendStatus::retrying;
        if (phase == Phase::ready && obs.pipe_ready) return UiBackendStatus::ready;
        return UiBackendStatus::enumerating;
    }

    return obs.pipe_ready ? UiBackendStatus::ready : UiBackendStatus::enumerating;
}

}  // namespace backend_status
