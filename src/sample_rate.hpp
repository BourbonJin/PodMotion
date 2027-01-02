// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace motion {
inline constexpr double ts1_ticks_per_sec = 3'913'250.0; // ~78,265 ticks per 20 ms

struct SamplingStatus {
    std::uint32_t requested_interval_us = 0;
    std::uint32_t sent_interval_us = 0;
    std::uint32_t observed_interval_us = 0;
    std::uint64_t generation = 0;
    bool retried = false;
    bool still_50hz = false;
};

// All changes run on the stream owner. Only successful writes begin a new
// measurement, and a retry stays in the same target/source generation.
class RateVerifier {
public:
    using Clock = std::chrono::steady_clock;
    const SamplingStatus& status() const { return status_; }
    void request(std::uint32_t interval) { status_.requested_interval_us = interval; }
    bool retry_due() const { return !status_.retried && slow_windows_ >= 2; }

    void sent(Clock::time_point now, bool retry = false) {
        if (!retry) ++status_.generation;
        status_.sent_interval_us = status_.requested_interval_us;
        status_.retried = retry;
        settle_until_ = now + std::chrono::milliseconds(300);
        reset_windows();
    }

    void observe(std::uint32_t ts1, Clock::time_point now) {
        using namespace std::chrono_literals;
        if (now < settle_until_ || !status_.sent_interval_us || retry_due()) return;
        if (window_ && now - last_frame_ > 250ms) reset_windows();
        last_frame_ = now;
        if (!window_) {
            window_ = now;
            previous_ = ts1;
            return;
        }

        // Unsigned differences span a 32-bit wrap. Missing clocks (all zero)
        // use the decoded subframe count, never AAP/UDP packet counts.
        const auto delta = ts1 - previous_;
        previous_ = ts1;
        ++frames_;
        if (ts1 || delta) has_clock_ = true;
        if (delta >= 2'000 && delta <= 1'000'000 && count_ < ticks_.size())
            ticks_[count_++] = delta;

        if (now - *window_ < 1s) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - *window_).count();
        auto& observed = status_.observed_interval_us;
        observed = 0;
        if (count_ >= 25) {
            auto mid = ticks_.begin() + count_ / 2;
            std::nth_element(ticks_.begin(), mid, ticks_.begin() + count_);
            observed = static_cast<std::uint32_t>(*mid * 1'000'000.0 / ts1_ticks_per_sec + 0.5);
        } else if (!has_clock_ && frames_ >= 25) {
            observed = static_cast<std::uint32_t>(elapsed / frames_);
        }
        const bool high = status_.sent_interval_us == 10'000 || status_.sent_interval_us == 16'667;
        if (high && observed >= 18'500 && observed <= 21'500) {
            slow_windows_ = std::min(2u, slow_windows_ + 1);
        } else {
            slow_windows_ = 0;
        }
        status_.still_50hz = status_.retried && slow_windows_ == 2;
        window_ = now;
        count_ = frames_ = 0;
        has_clock_ = false;
    }

private:
    void reset_windows() {
        window_.reset();
        count_ = frames_ = slow_windows_ = 0;
        has_clock_ = false;
        status_.observed_interval_us = 0;
        status_.still_50hz = false;
    }

    SamplingStatus status_;
    Clock::time_point settle_until_{}, last_frame_{};
    std::optional<Clock::time_point> window_;
    std::array<std::uint32_t, 256> ticks_{};
    std::size_t count_ = 0, frames_ = 0;
    std::uint32_t previous_ = 0;
    unsigned slow_windows_ = 0;
    bool has_clock_ = false;
};
}  // namespace motion
