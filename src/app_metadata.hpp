#pragma once

#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <string_view>

#include "udp_telemetry.hpp"

namespace app_meta {
inline constexpr wchar_t product_name[] = L"PodMotion";
inline constexpr wchar_t version_string[] = L"0.3.0";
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
};

inline std::wstring build_redacted_diagnostics(const DiagnosticInput& in) {
    (void)in.redacted_address_hint;
    (void)in.raw_device_name;

    wchar_t metrics[192]{};
    std::swprintf(metrics, std::size(metrics),
                  L"%.1f Hz | longest_gap=%lld ms | reconnects=%llu | yaw_bias=%+.3f deg/s",
                  std::isfinite(in.fps) ? in.fps : 0.0,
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
    out += L"\r\nUDP: ";
    out += telemetry::format_endpoint_summary(in.udp);
    out += L"\r\n";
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
