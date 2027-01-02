// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace motion {
inline constexpr std::uint8_t remotehid_service_marker = 128;

inline constexpr std::uint8_t remotehid_default_device = 7;

struct RemoteHidTarget {
    std::uint8_t device_id = remotehid_default_device;
    std::uint8_t side_flag = 0;  // 0 or 2 (2 * (side & 1))
    constexpr bool operator==(const RemoteHidTarget&) const = default;
};

struct SensorSource {
    std::uint8_t service;
    RemoteHidTarget hid{};
    constexpr bool operator==(const SensorSource&) const = default;
};

inline constexpr bool valid_sensor_service(std::uint8_t service) {
    return service == 6 || service == 14 || service == 15 || service == 16;
}

inline constexpr bool scannable_sensor_service(std::uint8_t service) {
    return service >= 1 && service <= 31;
}

inline constexpr std::array<std::uint8_t, 4> service_probe_order(std::uint8_t preferred = 16) {
    if (preferred == 15) return {15, 16, 14, 6};
    if (preferred == 14) return {14, 16, 15, 6};
    if (preferred == 6) return {6, 16, 15, 14};
    return {16, 15, 14, 6};
}

class ServiceProbe {
public:
    using Clock = std::chrono::steady_clock;
    enum class FallbackAction { none, switch_service, exhausted };

    explicit ServiceProbe(std::uint8_t preferred = 16, Clock::time_point started = Clock::now())
        : candidates_(service_probe_order(preferred)), active_{candidates_[0]}, started_at_(started) {}

    std::uint8_t current() const { return active_.service; }
    SensorSource source() const { return active_; }
    bool locked() const { return locked_; }
    std::size_t attempt_index() const { return index_; }

    bool accept_frame(std::uint8_t service, Clock::time_point now = Clock::now(), RemoteHidTarget hid = {}) {
        using namespace std::chrono_literals;
        if (!valid_sensor_service(service) && service != remotehid_service_marker) return false;
        const SensorSource frame{service, service == remotehid_service_marker ? hid : RemoteHidTarget{}};
        if (locked_ && frame != active_) {
            // Never migrate on a single late packet, a batch, or alternating candidates.
            if (candidate_ != frame || now - candidate_seen_ > 250ms) {
                candidate_ = frame;
                candidate_since_ = now;
            }
            candidate_seen_ = now;
            if (now - last_active_ <= 1500ms || now - candidate_since_ < 300ms) return false;
        }
        active_ = frame;
        locked_ = true;
        last_active_ = now;
        candidate_.reset();
        return true;
    }

    FallbackAction poll_fallback(Clock::time_point now,
                                 std::chrono::milliseconds window = std::chrono::seconds(4)) {
        if (locked_ || now - started_at_ < window) return FallbackAction::none;
        if (index_ + 1 < candidates_.size()) {
            ++index_;
            active_ = {candidates_[index_]};
            started_at_ = now;
            return FallbackAction::switch_service;
        }
        return FallbackAction::exhausted;
    }

private:
    std::array<std::uint8_t, 4> candidates_;
    std::size_t index_ = 0;
    SensorSource active_;
    std::optional<SensorSource> candidate_;
    Clock::time_point last_active_{}, candidate_since_{}, candidate_seen_{};
    bool locked_ = false;
    Clock::time_point started_at_;
};
}  // namespace motion
