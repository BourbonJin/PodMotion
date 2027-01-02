// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <istream>
#include <regex>
#include <string>
#include <string_view>

#include "sample_rate.hpp"
#include "udp_telemetry.hpp"

namespace app_meta {
inline constexpr wchar_t product_name[] = L"PodMotion";
inline constexpr wchar_t version_string[] = L"0.3.9";
inline constexpr wchar_t window_title[] = L"PodMotion";

inline constexpr wchar_t opentrack_download_url[] =
    L"https://github.com/opentrack/opentrack/releases/latest";

struct DiagnosticInput {
    std::wstring os_summary;
    std::wstring backend_status;
    std::wstring backend_phase;
    std::wstring backend_stage;
    bool pipe_ready = false;
    bool rollback_latched = false;
    bool reboot_pending = false;
    bool legacy_backend_present = false;
    bool device_paired = false;
    bool device_connected = false;
    std::uint64_t redacted_address_hint = 0;
    std::wstring raw_device_name;
    std::uint8_t active_service = 16;
    double fps = 0.0;
    long long longest_gap_ms = 0;
    std::size_t reconnects = 0;
    double yaw_drift_deg_s = 0.0;
    telemetry::UdpConfig udp{};
    unsigned target_rate_hz = 50;
    int udp_error = 0;
    std::uint8_t translation_mode = 0;
    motion::SamplingStatus sampling{};
};

inline std::string redacted_service_log_tail(std::istream& log) {
    constexpr std::streamoff read_limit = 8192;
    constexpr std::size_t output_limit = 3584, line_limit = 32;
    log.seekg(0, std::ios::end);
    const auto end = log.tellg();
    if (end <= 0) return {};
    const auto size = std::min(static_cast<std::streamoff>(end), read_limit);
    log.seekg(end - size);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    log.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(log.gcount()));
    std::string_view tail(bytes);
    if (end > read_limit) {
        const auto newline = tail.find('\n');
        if (newline == tail.npos) return {};
        tail.remove_prefix(newline + 1);
    }
    const auto last_complete = tail.rfind('\n');
    if (last_complete == tail.npos) return {};
    tail = tail.substr(0, last_complete);

    static const std::regex usb_instance(
        R"((USB[\\#]VID_[0-9A-F]{4}&PID_[0-9A-F]{4}(?:&MI_[0-9A-F]{2})?)([\\#])[^\s\\"'#,;)\]>]+)",
        std::regex::icase);
    static const std::regex mac(
        R"((?:[0-9A-F]{2}:){5}[0-9A-F]{2}|(?:[0-9A-F]{2}-){5}[0-9A-F]{2}|[0-9A-F]{12,})",
        std::regex::icase);
    static const std::regex profile_path(
        R"([A-Z]:[\\/](?:Users|Documents and Settings)[\\/].*)", std::regex::icase);

    std::string result;
    for (std::size_t count = 0; !tail.empty() && count < line_limit;) {
        const auto previous = tail.rfind('\n');
        auto line = previous == tail.npos ? tail : tail.substr(previous + 1);
        tail = previous == tail.npos ? std::string_view{} : tail.substr(0, previous);
        const auto end_of_text = line.find_last_not_of(" \t\r");
        if (end_of_text == line.npos) continue;
        line = line.substr(0, end_of_text + 1);
        std::string safe = "<oversized log line omitted>";
        if (line.size() <= output_limit) {
            safe = std::regex_replace(std::string(line), usb_instance, "$1$2<redacted>");
            safe = std::regex_replace(safe, mac, "XX:XX:XX:XX:XX:XX");
            safe = std::regex_replace(safe, profile_path, "<profile path redacted>");
            if (const auto control = safe.find("CTRL "); control != safe.npos) {
                if (const auto payload = safe.find(" data=", control); payload != safe.npos) {
                    safe.resize(payload);
                    safe += " data=<redacted>";
                }
            }
            for (char& ch : safe) {
                if (const auto c = static_cast<unsigned char>(ch); c < 0x20 || c >= 0x7f) ch = '?';
            }
        }
        if (result.size() + safe.size() + 2 > output_limit) break;
        result.insert(0, safe + "\r\n");
        ++count;
    }
    return result;
}

inline std::wstring build_redacted_diagnostics(const DiagnosticInput& in, std::istream* service_log = nullptr) {
    (void)in.redacted_address_hint;
    (void)in.raw_device_name;

    const wchar_t* lean_label = in.translation_mode == 1 ? L"pitch"
                              : (in.translation_mode == 2 ? L"latch"
                                 : (in.translation_mode == 3 ? L"hybrid" : L"off"));
    wchar_t metrics[256]{};
    std::swprintf(metrics, std::size(metrics),
                  L"%.1f Hz (target=%u Hz) | lean=%ls | longest_gap=%lld ms | reconnects=%llu | yaw_bias=%+.3f deg/s",
                  std::isfinite(in.fps) ? in.fps : 0.0,
                  in.target_rate_hz ? in.target_rate_hz : 50u,
                  lean_label,
                  in.longest_gap_ms,
                  static_cast<unsigned long long>(in.reconnects),
                  std::isfinite(in.yaw_drift_deg_s) ? in.yaw_drift_deg_s : 0.0);

    std::wstring out;
    out.reserve(512);
    out += L"PodMotion v";
    out += version_string;
    out += L" Diagnostics\r\nOS: ";
    out += in.os_summary.empty() ? L"Windows x64" : in.os_summary;
    out += L"\r\nBackend: ";
    out += in.backend_status;
    out += in.pipe_ready ? L" (pipe=ready" : L" (pipe=unavailable";
    if (!in.backend_phase.empty()) {
        out += L", phase=";
        out += in.backend_phase;
    }
    if (!in.backend_stage.empty()) {
        out += L", stage=";
        out += in.backend_stage;
    }
    if (in.rollback_latched) out += L", rollback=latched";
    if (in.reboot_pending) out += L", reboot=pending";
    out += L")";
    if (in.legacy_backend_present) {
        out += L" [legacy AirPodsDcsRadio detected]";
    }
    out += L"\r\nDevice: ";
    if (!in.device_paired) {
        out += L"none";
    } else {
        out += in.device_connected ? L"connected" : L"paired-disconnected";
        out += L" [MAC=XX:XX:XX:XX:XX:XX, Name=<redacted>]";
    }
    out += L"\r\nService: ";
    out += std::to_wstring(in.active_service);
    out += L"\r\nStream: ";
    out += metrics;
    if (in.sampling.sent_interval_us) {
        const auto& rate = in.sampling;
        out += L"\r\nSampling: requested_interval_us=" + std::to_wstring(rate.requested_interval_us)
             + L" sent_interval_us=" + std::to_wstring(rate.sent_interval_us)
             + L" observed_interval_us=" + (rate.observed_interval_us ? std::to_wstring(rate.observed_interval_us) : L"unknown")
             + L" generation=" + std::to_wstring(rate.generation)
             + L" retries=" + std::to_wstring(rate.retried ? 1 : 0);
    }
    out += L"\r\nUDP: ";
    out += telemetry::format_endpoint_summary(in.udp);
    if (in.udp_error != 0) {
        out += L" [sendto_err=" + std::to_wstring(in.udp_error) + L"]";
    }
    out += L"\r\n";
    if (service_log) {
        const auto tail = redacted_service_log_tail(*service_log);
        if (!tail.empty()) {
            out += L"\r\nServiceLogTail:\r\n";
            out.append(tail.begin(), tail.end());
        }
    }
    return out;
}

inline std::wstring build_python_udp_example(std::uint16_t json_port) {
    return L"import json, socket\r\n"
           L"\r\n"
           L"sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)\r\n"
           L"sock.bind(('127.0.0.1', " + std::to_wstring(json_port) + L"))\r\n"
           L"\r\n"
           L"while True:\r\n"
           L"    frame = json.loads(sock.recv(2048).decode('utf-8'))\r\n"
           L"    e = frame['euler_deg']\r\n"
           L"    print(f\"seq={frame['seq']} yaw={e['yaw']:+.1f} pitch={e['pitch']:+.1f} roll={e['roll']:+.1f}\")\r\n";
}
}  // namespace app_meta
