// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "battery.hpp"
#include "head_pose.hpp"
#include "sample_rate.hpp"
#include "udp_telemetry.hpp"

namespace tracker {
inline constexpr std::uint32_t default_sample_interval_us = 20'000;
inline constexpr std::uint32_t balanced_sample_interval_us = 16'667;
inline constexpr std::uint32_t high_refresh_sample_interval_us = 10'000;

struct Cancelled {};

class PoseUnavailable : public std::runtime_error {
public:
    enum class Reason { reopen_channel, services_exhausted };
    explicit PoseUnavailable(Reason why, bool saw_battery = false)
        : std::runtime_error(why == Reason::reopen_channel ? "No initial pose frames; reopening the AAP channel"
                                                           : "No WinUSB pose frames across services 16, 15, 14, and 6"),
          reason(why),
          had_battery(saw_battery) {}
    const Reason reason;
    const bool had_battery;
};

struct Device {
    std::uint64_t address;
    std::wstring name;
    bool connected;
};

std::vector<Device> devices();

class Stream {
public:
    Stream(std::uint64_t address, std::uint8_t service, HANDLE stop,
           std::uint32_t interval_us = default_sample_interval_us);
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    void select_source(motion::SensorSource source);
    void select_service(std::uint8_t service) { select_source({service}); }
    void set_interval(std::uint32_t interval_us);
    void nudge_service(bool retry = false);
    void observe_rate(std::uint32_t ts1, motion::RateVerifier::Clock::time_point now) { rate_.observe(ts1, now); }
    bool retry_due() const { return rate_.retry_due(); }
    const motion::SamplingStatus& sampling() const { return rate_.status(); }
    void request_remotehid_devices();
    void enable_remotehid(motion::RemoteHidTarget target) { select_source({motion::remotehid_service_marker, target}); }
    bool remotehid_active() const { return service() == motion::remotehid_service_marker; }
    std::uint8_t service() const { return control_.target().service; }
    std::uint32_t interval_us() const { return sampling().sent_interval_us; }
    motion::Bytes receive(std::span<std::uint8_t> buffer, DWORD timeout_ms);
private:
    void send_packet(motion::Bytes bytes, HANDLE cancel);

    HANDLE channel_ = INVALID_HANDLE_VALUE;
    HANDLE io_event_ = nullptr;
    HANDLE stop_;
    motion::SensorControl control_;
    motion::RateVerifier rate_;
};

enum class State { centering, waiting, tracking };

struct Update {
    State state;
    std::array<double, 6> pose{};
    double rate = 0;
    std::size_t packets = 0;
    airpods::BatteryLevels battery{};
    std::chrono::milliseconds longest_gap{};
    std::optional<std::chrono::steady_clock::time_point> first_frame{}, last_frame{};
    std::size_t recenters = 0;
    std::uint8_t service = 16;
    double yaw_drift_rate = 0;
    int udp_error = 0;
    motion::SamplingStatus sampling{};
};

struct Controls {
    std::atomic_bool invert_roll{true};
    std::atomic_bool recenter{false};
    std::atomic_bool hold_center{false};
    std::atomic_bool compensate_yaw_drift{true};
    std::atomic<std::uint8_t> translation_mode{0};
    std::atomic<std::uint32_t> sample_interval_us{default_sample_interval_us};

    void apply_udp(const telemetry::UdpConfig& cfg) noexcept {
        udp_.store(telemetry::pack_udp_config(cfg), std::memory_order_relaxed);
    }

    telemetry::UdpConfig current_udp() const noexcept {
        return telemetry::unpack_udp_config(udp_.load(std::memory_order_relaxed));
    }

private:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::atomic<std::uint64_t> udp_{telemetry::pack_udp_config(telemetry::UdpConfig{})};
};

// A client may consume a raw frame and request neutral output while calibrating.
struct SampleFeedback {
    bool neutral_output = false;
    std::optional<motion::Rotation> preview_neutral{};
};

using SampleHandler = std::function<SampleFeedback(const motion::Rotation&, std::chrono::steady_clock::time_point)>;
using PoseHandler = std::function<void(const std::array<double, 6>&)>;

head_pose::Axes load_axes(const std::filesystem::path& path);
std::size_t bridge(std::uint64_t address, const head_pose::Axes& axes, int seconds, HANDLE stop,
                   const std::function<void(const Update&)>& report, Controls* controls = nullptr,
                   const SampleHandler& sample = {}, const PoseHandler& on_pose = {},
                   std::uint8_t preferred_service = 16, bool reopen_silent_channel = false);
}  // namespace tracker
